# Logic-analyzer captures (plans; captures pending hardware)

Analyzer: 8-channel FX2 (sigrok `fx2lafw`). Ground at the Discovery's GND
header, not at the CAN module. Every committed capture gets a section here
with: commit hash, build flags, sample rate, channel map, what it proves,
and the command that reproduces the analysis (TA-TRC-05).

## Channel map (spec 4.2)

| Channel | Pin | Signal |
|---|---|---|
| D0, D1, D2 | PE8, PE9, PE10 | running task trace ID, written in one BSRR store |
| D3 | PE11 | ISR active (nesting counted) |
| D4 | PE12 | tick pulse; low while in Stop or Sleep |
| D5 | PE13 | experiment marker (job, mutex held, erase window) |
| D6 | PD1 | CAN1_TX, MCU side of the transceiver |
| D7 | PA2 or PD0 | USART2_TX or CAN1_RX, per capture |

Command pattern:

```bash
sigrok-cli -d fx2lafw --config samplerate=12m --channels D0-D7 --time 5s -o captures/<name>.sr
sigrok-cli -i captures/<name>.sr -O vcd > /tmp/<name>.vcd
python3 tools/trace/la2stats.py /tmp/<name>.vcd --task 3
```

12 MS/s (83 ns) for long captures, 24 MS/s for short ISR captures: an FX2
on a busy USB host can drop samples at 24 MS/s on 8 channels.

## Planned captures

| File | Test | Image and flags | Rate, length | Shows |
|---|---|---|---|---|
| m1-first-switch.sr | M1 | demos/tk_blinky | 12 MS/s, 2 s | the first task switches on D0..D2 |
| t-la-01-steady.sr | T-LA-01 | node, TRACE_ENABLE 1, marker = acc_task job | 12 MS/s, 60 s | per-task response against RTA, CPU load, telemetry jitter on D6 |
| t-la-02-latency.sr | T-LA-02 | node, TIM output looped to EXTI on D7 | 24 MS/s, 5 s | interrupt latency with and without BASEPRI sections |
| t-la-03-inversion-freertos.sr | T-LA-03 | demos/frt_inversion | 24 MS/s, 5 s | binary semaphore (unbounded) against mutex (bounded) |
| t-la-04-inversion-tk.sr | T-LA-04 | demos/tk_inversion | 24 MS/s, 5 s | tk with and without inheritance, the chain; marker high while L holds the lock |
| t-la-05-tick-{100,1000,10000}.sr | T-LA-05 | tk_blinky at each TK_TICK_HZ | 24 MS/s, 2 s | tick ISR duration and overhead |
| t-la-06-tickless.sr | T-LA-06 | node, tickless Stop, PPK2 digital in | 12 MS/s, 10 s | Stop periods on D4 aligned with current |
| t-la-07-overrun.sr | T-LA-07 | node debug, RID 0xF0F0 inflates acc_task | 12 MS/s, 5 s | overrun then deadline miss, events on the UART decode |
| t-la-08-erase.sr | T-LA-08 | node, update in progress | 12 MS/s, 10 s | all pins frozen during a sector erase, NRC 0x78 on D6 before |
| t-la-09-overhead.sr | T-LA-09 | fixed workload, TRACE_ENABLE 1 and 0 | 24 MS/s, 5 s | instrumentation cost |

Emulators cannot produce any of these: QEMU and Renode do not model cycle
timing, wait states or interrupt latency (docs/emulator-vs-hardware.md, K1).
