# Latency results

Results of the real-time study of spec section 6.11 (RT-LAT-01 to
RT-LAT-07). **Status: pending hardware.** Nothing has been measured on the
board. Every table below is a template; real-time numbers come from the
BeagleBone Black only, never from QEMU (`docs/emulator-vs-hardware.md`,
row 12). The one QEMU result, the RT smoke test in the next section, shows
that the RT kernel and the bench work; it is not a latency result.

## QEMU smoke test of the RT kernel (spec 8a, M10 Me)

`test/qemu/test_rt_smoke.py` boots `qemu_arm_gateway_rt_defconfig` in QEMU
(`virt`, `-cpu cortex-a15 -smp 1`, TCG) and checks three things:

1. The RT kernel booted. `uname -v` carries `PREEMPT_RT`, and the running
   config (`/proc/config.gz`) has `CONFIG_PREEMPT_RT=y`.
2. IRQ handlers run as threads. `/proc/*/comm` lists `irq/NN-...` threads
   for every device, for example `irq/37-can0` and `irq/39-gw-status`.
3. The bench runs end to end. `run-latency.sh idle 60` classifies the
   kernel as `rt`, runs `cyclictest -m -p 95 -i 1000 -h 1000 -q -D 60`, and
   writes the histogram, the summary, the config and the system lines under
   `/data/rt/`.

Result of the run: **PASS** (218 s including the boot). The
boot ended `running` with no failed unit. The cyclictest summary of that
run:

| Run | Min (us) | Avg (us) | Max (us) | Overflows (> 1000 us) |
|---|---|---|---|---|
| QEMU TCG, idle, 60 s (smoke only) | 22 | 425 | 190822 | 593 |

**These numbers are not a latency measurement.** QEMU emulates the CPU in
software (TCG) on a shared, loaded build host. The figures show the host's
scheduling of the emulator thread, not the kernel's latency: a maximum of
190 ms and 593 overflows mean only that the emulator thread was descheduled.
They must not be compared with board results or published as RT latency.
The board numbers come from T-HIL-33 to T-HIL-35 and are pending hardware.

What the smoke run did find, and what was fixed for it:

- `run-latency.sh` stopped under `set -e` on a machine without cpufreq,
  because the governor line ended in a failing `cat`. QEMU `virt` has no
  cpufreq, so the bench never started. Fixed; `system.txt` now
  says `governor: none (no cpufreq)`.
- Earlier RT images rebooted the guest right after login: `gw-health` was
  installed without its execute bit, failed, and `FailureAction=reboot`
  restarted the system. Fixed in the image (mode 0755) before this run.
- Under heavy host load, udev coldplug of the RT image in TCG took more than
  the 20 min device timeout and the boot ended in emergency mode. The test
  fails at once with that reason rather than waiting for its login timeout.

Captures of the passing run, in `rt-smoke-captures/`: `uname.txt`,
`irq-threads.txt`, `histogram.txt`, `summary.txt`, `config.txt`,
`system.txt`, `boot-state.txt`, `boot-warnings.txt`.

## Setup to record with every run

| Item | Value |
|---|---|
| Board, silicon revision | pending hardware |
| Kernel version and variant | Linux 7.3.4: stock (`bbb_gateway_defconfig`), `CONFIG_PREEMPT` (`bbb_gateway_preempt_defconfig`), `CONFIG_PREEMPT_RT` (`bbb_gateway_rt_defconfig`) |
| Preemption model of the stock kernel | `PREEMPT_VOLUNTARY` (from `omap2plus_defconfig`, as the QEMU build's `.config` shows); confirm from `/proc/config.gz` on the board |
| `CONFIG_HZ` | 1000 (`linux-base.fragment`) |
| CPU frequency governor | `performance`, set by `run-latency.sh` for every run |
| cpuidle | on, and once with `cpuidle.off=1` to quantify it |
| Command | `cyclictest -m -p 95 -i 1000 -h 1000 -q -D <duration>` (`tools/rt-bench/run-latency.sh`) |
| Load profile | `tools/rt-bench/load-profile.sh`: `stress-ng --cpu 1 --io 1 --vm 1 --vm-bytes 64M`, `hackbench` loops, CAN at 90% bus load from the PC adapter, AS7341 buffer at 10 scans per second, `iperf3`, SD writes with `dd oflag=direct` |
| Raw data | `/data/rt/<kernel>-<load>-<date>/` on the board, copied to `test/results/<date>/` |
| Histogram overflow count | must be checked for every run (values above 1000 us land in the overflow bucket) |

The three kernels differ only in the preemption model: `linux-preempt.fragment`
and `linux-rt.fragment` change nothing else (the RT fragment no longer
changes the default cpufreq governor), and `test_config_lint.py` checks
that. The `CONFIG_PREEMPT` image has not been built yet.

## cyclictest matrix (RT-LAT-01 to RT-LAT-05; T-HIL-33, T-HIL-34)

<!-- latency-table -->
| Kernel | Load | Duration | Min (us) | Avg (us) | p99.9 (us) | p99.99 (us) | Max (us) | Overflows |
|---|---|---|---|---|---|---|---|---|
| stock | idle | 1 h | pending hardware | | | | | |
| stock | load | 1 h | pending hardware | | | | | |
| PREEMPT | idle | 1 h | pending hardware | | | | | |
| PREEMPT | load | 1 h | pending hardware | | | | | |
| PREEMPT_RT | idle | 1 h | pending hardware | | | | | |
| PREEMPT_RT | load | 1 h | pending hardware | | | | | |
| PREEMPT_RT | load | 12 h | pending hardware | | | | | |
<!-- /latency-table -->

Histograms (log scale, from `tools/plot-latency.py`) go next to this file
as `latency-<kernel>-<load>.png`, made by `tools/plot-latency.py`, which
also rewrites the table above between its `latency-table` markers (`--md`).

## Worst case traced (RT-LAT-06; T-HIL-35)

Pending hardware. Run `cyclictest -b <threshold> --tracemark` with ftrace on
the RT kernel under load, commit the trace excerpt, and explain the path
that caused the worst latency here.

## Priority map on the RT kernel

Pending hardware. Record the priorities of the DCAN IRQ thread, the I2C2
IRQ thread, the AS7341 IRQ thread and gatewayd, as `ps -eLo
pid,cls,rtprio,comm` shows them, and any change made with `chrt` (spec
section 6.6).

## CAN end-to-end latency (RT-LAT-07; T-LA-05)

| Kernel | Frames | Min (us) | Median (us) | p99.9 (us) | Max (us) |
|---|---|---|---|---|---|
| stock | 10,000 | pending hardware | | | |
| PREEMPT_RT | 10,000 | pending hardware | | | |

Planned method (stage 3): the node toggles a GPIO when it queues a frame,
the gateway toggles P8.14 when the frame reaches user space, and the logic
analyzer measures the difference (capture plan in `test/captures/README.md`).
**Deferred to stage 3.** `bbb-gw-status.dtso` muxes and reserves the P8.14
pad, but nothing in stage 2 drives it: gatewayd has no trace-pin code, and
its unit allows only `char-iio` devices, so driving the pin needs a
`gpiochip` device grant and a config option as well. Until then this table
stays empty and T-LA-05 cannot run.

## Driver tests on the RT kernel (T-HIL-32)

Pending hardware: the AS7341 and gw-status tests repeated on
`bbb_gateway_rt_defconfig`, because spinlocks become sleeping locks and IRQ
handlers run in threads under PREEMPT_RT.

## What to expect, without inventing a number

Published long-term measurements on Cortex-A8 class boards (OSADL latency
plots, spec reference 33) show RT maxima in the tens of microseconds up to
around 100 us, and non-RT kernels under load reaching hundreds of
microseconds to milliseconds. This board's numbers will be recorded above
when measured; until then there are none.
