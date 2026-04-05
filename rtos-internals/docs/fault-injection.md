# Fault injection (spec 7.6)

Host parts run in CI; board parts are operator-driven procedures, pending
hardware (`tests/hil/test_la_power_fi.py` lists them).

| ID | Injection | Expected detection | Host or emulation today | Board procedure |
|---|---|---|---|---|
| T-FI-01 | inflate acc_task by 12 ms per job | OVERRUN then DEADLINE_MISS, counters in TIMING_STATS | monitors: T-HOST-20 | debug build; `31 01 F0F0 01 02 00002EE0` (operand 2: the task index of acc_task in taskset.yaml order) in the extended session; capture T-LA-07 |
| T-FI-02 | inflate the supervisor or isotp_rx so a lower task misses | miss in the lower task, as RTA predicts | RTA miss detection: T-HOST-10 | `31 01 F0F0 01 00 <us>` (supervisor); watch TIMING_STATS byte 3 |
| T-FI-03 | stop env_task checking in | breadcrumb names env_task, IWDG reset, cause IWDG, NODE_FAULT after reboot | supervisor: T-HOST-17 | `31 01 F0F0 02 05 00000000` (env_task); reset within the IWDG timeout (5.6 to 15.4 s) |
| T-FI-04 | spin forever in a priority-6 ISR | IWDG reset without a breadcrumb | n/a | debug build hook on EXTI0 |
| T-FI-05 | recursion overflow in a task | stack overflow hook (method 2) or MPU guard, crash record | tk: T-QEMU-07, T-QEMU-08 | debug build task with unbounded recursion |
| T-FI-06 | null write and jump to an invalid address | repo 1's crash record plus the RTOS extension; addr2line resolves the PC | crash extension: T-HOST-21, crashdec: pytest | read DID 0xFD23, run `tools/crash/crashdec.py --elf` |
| T-FI-07 | wrong-key image; lower security counter | FF01 fails, no trial requested, slot marked empty | T-HOST-13 (status 0x01 and 0x02) | images from repo 2's signing tool |
| T-FI-08 | power cut at random points of the update | never boots an unverified image | agent abort paths: T-HOST-13 | repo 2's power-cut harness |
| T-FI-09 | drop ISO-TP frames; tester vanishes | sequence abort; N_Cr; S3 back to default; slot empty | T-HOST-11, T-HOST-13 (S3 abort) | candump plus a filtering tester |
| T-FI-10 | random and malformed UDS requests | only NRCs, no fault, no hang | 1,000,000 host cases (test_uds_fuzz); Renode tester | 10,000 cases over can-isotp |
