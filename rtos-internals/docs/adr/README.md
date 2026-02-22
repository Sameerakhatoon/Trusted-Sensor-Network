# Architecture decision records

Each record: context, options, decision, consequences. The full text of
ADR-001 to ADR-010 is in the specification (section 5.6); these files record
the decision as built, with what changed during the build.

| ADR | Decision | Status as built |
|---|---|---|
| 001 | FreeRTOS, not Zephyr, as the product RTOS | built on FreeRTOS-Kernel V11.1.0 (LTS line), port unmodified |
| 002 | Deadline-monotonic priorities generated from one YAML | `tools/rta/rta.py` from `app/config/taskset.yaml`; the supervisor pinned on top |
| 003 | Interrupt bands 0-4 / 5-14 / 15 | `docs/design/irq-priorities.md`; checked at boot |
| 004 | Tickless idle in Stop with the RTC wakeup timer | `app/os/os_hooks.c` and `app/hal/node_hal.c`; threshold an estimate until T-PWR-05 |
| 005 | The application erases and programs the inactive slot, accepting the stall | erase one sector per UDS step with NRC 0x78, supervisor maintenance window, IWDG 5.6 to 15.4 s |
| 006 | Link repo 2's lib/bootstate | `app/boot_glue.c`: bs_mark_empty before erase, bs_mark_pending as the trial request, bs_confirm_current after health |
| 007 | Static allocation only | `configSUPPORT_DYNAMIC_ALLOCATION 0`; stacks and kernel objects in CCM |
| 008 | E2E counter and CRC-8 on telemetry | `app/config/can_ids.yaml`, golden vectors shared with repo 4 |
| 009 | GPIO trace pins first | trace macros drive PE8 to PE13; SystemView optional |
| 010 | tk numbering like FreeRTOS, 32-bit ready map with CLZ | `kernel/tk/sched.c` |

## ADR-011 (new): the update agent runs inside uds_server

- Context: the spec listed a separate `upd_agent` task. Every download step
  is synchronous with its UDS request: the tester waits for the response.
- Decision: the agent's functions run in `uds_server`. The task set charges
  10.5 ms per 2 KB block to `uds_server` in download mode, at most once per
  290 ms (293 consecutive frames at STmin 1 ms).
- Consequence: one fewer stack and hand-off. The first model, with the
  block every 10 ms, put `uds_server` above 100 percent and made the low
  tasks miss; the analysis caught it.

## ADR-012 (new): interim drivers until repo 1's land

- Context: repo 1 has clock, GPIO, UART, flash, CRC, MPU and
  crash records, but no CAN, SPI, I2C, IWDG or RTC driver yet.
- Decision: `app/hal/node_hal.c` holds register-level shims from RM0090
  behind one header; nothing else touches those registers.
- Consequence: polled sensor reads (no FIFO and DMA path yet), an RTC early
  wake that is estimated, not read, and no RTOS hook in repo 1's fault
  handler (the RTOS extension is written only on the RTOS-detected faults).
  Each is replaced when repo 1's driver exists.
