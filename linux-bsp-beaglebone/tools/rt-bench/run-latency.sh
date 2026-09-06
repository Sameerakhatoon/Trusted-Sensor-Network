#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# One cyclictest run of the RT-LAT matrix (RT-LAT-04):
#   run-latency.sh <idle|load> <duration, e.g. 1h> [label]
# Results go to /data/rt/<kernel>-<load>-<date>/: the histogram, the
# summary, the kernel config and the governor, for tools/plot-latency.py.
# The governor is fixed to performance for every run.
set -eu
load=${1:?idle or load}
dur=${2:?duration}
label=${3:-}
kernel=$(uname -r)
case "$(uname -v)" in *PREEMPT_RT*) kind=rt ;; *PREEMPT*) kind=preempt ;; *) kind=stock ;; esac
out=${RT_OUT_DIR:-/data/rt}/${kind}-${load}-$(date +%Y%m%d-%H%M%S)${label:+-$label}
mkdir -p "$out"
# Under set -e every step must succeed even where a part is absent: QEMU
# virt has no cpufreq, and the missing governor file used to end the run
# here before cyclictest started (T-RT-SMOKE).
gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
	if [ -w "$g" ]; then echo performance >"$g"; fi
done
{
	uname -a
	cat /proc/cmdline
	if [ -r "$gov" ]; then echo "governor: $(cat "$gov")"; else echo "governor: none (no cpufreq)"; fi
} >"$out/system.txt"
if [ -r /proc/config.gz ]; then
	zcat /proc/config.gz | grep -E "PREEMPT|HZ_|CPU_IDLE|CPU_FREQ" >"$out/config.txt" || true
fi
if [ "$load" = load ]; then
	load-profile.sh start
	trap 'load-profile.sh stop' EXIT
fi
# -m lock memory, -p 95 SCHED_FIFO 95, -i 1000 us interval, -h 1000 us
# histogram (values beyond land in the overflow count, which is checked)
cyclictest -m -p 95 -i 1000 -h 1000 -q -D "$dur" >"$out/histogram.txt"
grep -E "^# (Min|Avg|Max|Histogram Overflows)" "$out/histogram.txt" | tee "$out/summary.txt"
echo "results in $out ($kind kernel $kernel)"
