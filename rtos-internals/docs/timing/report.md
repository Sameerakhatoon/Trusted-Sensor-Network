# Timing analysis report (M12; measured columns pending hardware)

Method and assumptions: `method.md`. The analysis itself is generated in
`rta-report.md` from `app/config/taskset.yaml` by `tools/rta/rta.py`; today it
runs on **budget values (estimates)**, and CI gates on them (T-SA-05).

## Task set and predictions

See `rta-report.md` for both modes. With the budgets, normal mode uses 8.8
percent of the CPU with margin and every task meets its deadline with wide
slack; download mode is the hard case because uds_server carries the
update agent's 2 KB program and read-back (10.5 ms budget, at most once per
290 ms).

## Measured against predicted (TA-RTA-04)

| Task | T (ms) | D (ms) | Observed WCET (us) | Predicted R (ms) | Measured max R (ms, pins, 1 h) | Within? |
|---|---|---|---|---|---|---|
| supervisor | 250 | 5 | pending | see rta-report | pending | |
| isotp_rx | 1 | 1 | pending | | pending | |
| acc_task | 20 | 10 | pending | | pending | |
| can_tx | 10 | 10 | pending | | pending | |
| env_task | 100 | 50 | pending | | pending | |
| uds_server | 10 / 290 | 50 | pending | | pending | |
| health_task | 1000 | 1000 | pending | | pending | |
| logger_task | 1000 | 1000 | pending | | pending | |

Sources when the board arrives: T-HIL-09 (DWT WCET under the stress
profile), T-LA-01 (response times from the pins, `la2stats.py`).

## Priority inversion (TA-INV)

In emulation (T-QEMU-09, deterministic `-icount`, ticks of 0.1 ms, these are
logic checks, not timings): with inheritance H waited 15 ticks (L's
remaining 1.5 ms critical section), without it at least M's 500 ticks, and
through the two-mutex chain L ran at H's priority. On the board: T-LA-03 and
T-LA-04 captures, pending.

## Stacks and CPU load (TA-STK)

Static budgets in `taskset.yaml` (`stack_words`); `-fstack-usage` output is
produced by the firmware build (`build/stm32f407/app/**/*.su`). Measured high
water marks come from DID 0xFD21 after the soak (T-HIL-09), pending.

## Overruns and deadline misses (TA-REL)

Detection logic is tested on the host (T-HOST-20: overrun once per job,
miss, escalation after three) and runs in the firmware in every build. The
injected runs (T-FI-01, T-FI-02 through RID 0xF0F0 in debug builds) and the
T-LA-07 capture are pending hardware.
