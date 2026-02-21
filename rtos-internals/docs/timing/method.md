# Timing method (TA-RTA-06)

**A measured WCET is an observation, not a bound.** Everything in the
timing report rests on these assumptions:

1. **Measurement.** Each task's execution time per job is the sum of its run
   slices between switch-in and switch-out, read from the DWT cycle counter
   in the trace hooks, so preemption is excluded (TA-RTA-01). The maximum
   observed value is the observed WCET.
2. **Stress profile** (TA-RTA-02). All tasks active; a tester polling UDS at
   its maximum rate; for the download mode, an update in progress; the CAN
   bus at 60 percent from a second node or the CANable; the flash ART caches
   reset (FLASH_ACR DCRST and ICRST) before the run. A measurement taken
   under a lighter load does not support the analysis.
3. **Margin.** Every C in the analysis is the observed WCET times 1.2
   (`margin` in `taskset.yaml`).
4. **What changes the numbers.** Cache state (ART accelerator), flash wait
   states (5 at 168 MHz), interrupt load, the trace instrumentation itself
   (measured by T-LA-09 and stated with every capture), and the compiler
   options of the build measured. A change to any of them invalidates the
   measured C values.
5. **What the analysis covers.** Fixed-priority preemptive response-time
   analysis with release jitter, blocking (mutexes, kernel critical
   sections, the flash word-program stall in download mode) and interrupt
   interference (`tools/rta/rta.py`). The sector erase is not analysed: it
   stalls the CPU for 1 to 2 s and is declared as a maintenance window
   (ADR-005).
6. **Emulators.** QEMU and Renode do not model cycle timing. No emulator
   number enters `taskset.yaml`; emulator figures appear only as labelled
   estimates.

The CI gate (T-SA-05) runs the analysis on the committed values: the budgets
until the first hardware run, then `measured_c_us` from the last HIL log.
